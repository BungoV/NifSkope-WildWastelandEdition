/* lane VKFAR1 round 2 (row G3, 2026-11-13): what the far cards (impostor_cellinstez) need on the present device before
 * they can draw there. Included once by vkpresent.cpp after vkfardots.inc (it reads that file's anonymous-namespace
 * parts: Shared, sharedFree, memType, oneShot, imageView, vkFormatOf).
 * 1. twins sharedTarget does not make: the card sheets' BC formats (GL's compressed names) and cube-map arrays (the
 *    placed lights' shadow cubes, GL_DEPTH_COMPONENT16). Same contract as sharedTarget (one image both APIs see, keyed,
 *    GENERAL on both sides, GL copies into it), its own key map so sharedTarget's twins and stats stay as they were.
 * 2. texel buffers both APIs see (farTexelBuffer). 3. the cards' descriptor set, reflected from their module (farCardsSet). */
#include "features/vkframe/farcards_view_ps.spv.h"
#include "features/vkframe/farcards_view_vs.spv.h"  // lane VKFAR2: impostor_instez_vs, its bindings 0 / 32 / 96 / 97 in the same set
#include "features/vkframe/farcards_view_rt_ps.spv.h"  // lane VKFLIGHT17: the RT (all-on) and DG twins, t0..t51
#include "features/vkframe/farcards_view_dg_ps.spv.h"
namespace
{
constexpr GLenum kFcCubeArray = 0x9009, kFcBindingCubeArray = 0x900A, kFcDepth16 = 0x81A5;
constexpr std::uint32_t kFcSets = 256;  // lane VKFAR2: descriptor sets, one a card set drawn in a pass (more: GL draws the pass)
constexpr GLenum kFcCube = 0x8513, kFcBindingCube = 0x8514;  // lane VKOBJ5: TEXTURE_CUBE_MAP / its binding

struct FcFormat
{
	VkFormat fmt;
	int block;  // bytes per 4x4 block (BC), 0: per texel below
	int texel;
	bool depth;
};

// GL's internal format -> the twin's (BC: S3TC, RGTC, BPTC names; the depth cube; else sharedTarget's colour formats)
FcFormat fcFormat( GLenum f )
{
	switch ( f ) {
	case 0x83F0: return { VK_FORMAT_BC1_RGB_UNORM_BLOCK, 8, 0, false };
	case 0x83F1: return { VK_FORMAT_BC1_RGBA_UNORM_BLOCK, 8, 0, false };
	case 0x8C4C: return { VK_FORMAT_BC1_RGB_SRGB_BLOCK, 8, 0, false };
	case 0x8C4D: return { VK_FORMAT_BC1_RGBA_SRGB_BLOCK, 8, 0, false };
	case 0x83F2: return { VK_FORMAT_BC2_UNORM_BLOCK, 16, 0, false };
	case 0x8C4E: return { VK_FORMAT_BC2_SRGB_BLOCK, 16, 0, false };
	case 0x83F3: return { VK_FORMAT_BC3_UNORM_BLOCK, 16, 0, false };
	case 0x8C4F: return { VK_FORMAT_BC3_SRGB_BLOCK, 16, 0, false };
	case 0x8DBB: return { VK_FORMAT_BC4_UNORM_BLOCK, 8, 0, false };
	case 0x8DBC: return { VK_FORMAT_BC4_SNORM_BLOCK, 8, 0, false };
	case 0x8DBD: return { VK_FORMAT_BC5_UNORM_BLOCK, 16, 0, false };
	case 0x8DBE: return { VK_FORMAT_BC5_SNORM_BLOCK, 16, 0, false };
	case 0x8E8F: return { VK_FORMAT_BC6H_UFLOAT_BLOCK, 16, 0, false };
	case 0x8E8E: return { VK_FORMAT_BC6H_SFLOAT_BLOCK, 16, 0, false };
	case 0x8E8C: return { VK_FORMAT_BC7_UNORM_BLOCK, 16, 0, false };
	case 0x8E8D: return { VK_FORMAT_BC7_SRGB_BLOCK, 16, 0, false };
	case kFcDepth16: return { VK_FORMAT_D16_UNORM, 0, 2, true };
	default: break;
	}
	bool depth = false;
	const VkFormat c = vkFormatOf( f, depth );
	if ( c == VK_FORMAT_UNDEFINED || depth )
		return { VK_FORMAT_UNDEFINED, 0, 0, false };
	const int texel = c == VK_FORMAT_R32G32B32A32_SFLOAT ? 16 : c == VK_FORMAT_R16G16B16A16_SFLOAT || c == VK_FORMAT_R32G32_SFLOAT
		|| c == VK_FORMAT_R32G32_UINT ? 8 : c == VK_FORMAT_R8_UNORM || c == VK_FORMAT_R8_UINT ? 1 : c == VK_FORMAT_R8G8_UNORM ? 2 : 4;  // lane VKWATER2: + the integer rows
	return { c, 0, texel, false };
}

// 2. a texel buffer both APIs see (cellCluster int4, cellLights / cellFarSlots / cellFarRecs float4): the present device
//    makes the buffer on exportable memory, GL imports it (glBufferStorageMemEXT) and views it as GL_TEXTURE_BUFFER.
struct FcBuf
{
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBufferView view = VK_NULL_HANDLE;
	VkDeviceSize bytes = 0;
	std::uint8_t * mapped = nullptr;  // Wave 151B: persistently mapped HOST_COHERENT pointer for <= 8 MB native buffers
	GLuint glBuf = 0, glTex = 0, obj = 0;
	GLenum glFmt = 0;
	void * glCtx = nullptr;
	double mb = 0.0;
};

// entry points nothing else on the present device or in vkpresent.cpp's Gl loads (read on first use, GL per context)
struct FcDev
{
	PFN_vkCreateBufferView vkCreateBufferView = nullptr;
	PFN_vkDestroyBufferView vkDestroyBufferView = nullptr;
	PFN_vkCmdCopyBuffer vkCmdCopyBuffer = nullptr;
	VkDevice dev = VK_NULL_HANDLE;
	std::uint32_t maxTexels = 0;
	void * glCtx = nullptr;
	void( WINAPI * genBuffers )( GLsizei, GLuint * ) = nullptr;
	void( WINAPI * deleteBuffers )( GLsizei, const GLuint * ) = nullptr;
	void( WINAPI * bindBuffer )( GLenum, GLuint ) = nullptr;
	void( WINAPI * bufferStorageMem )( GLenum, std::intptr_t, GLuint, GLuint64 ) = nullptr;
	void( WINAPI * texBuffer )( GLenum, GLenum, GLuint ) = nullptr;
};

// bytes of one layer of one level as vkCmdCopyImageToBuffer packs it
VkDeviceSize fcLayerBytes( const FcFormat & f, int w, int h )
{
	if ( f.block )
		return VkDeviceSize( ( w + 3 ) / 4 ) * VkDeviceSize( ( h + 3 ) / 4 ) * VkDeviceSize( f.block );
	return VkDeviceSize( w ) * VkDeviceSize( h ) * VkDeviceSize( f.texel );
}

struct FarCards
{
	std::map<std::uintptr_t, Shared> twins;
	std::map<std::uintptr_t, std::uint64_t> twinGen;  // lane VKFAR4: sharedGen() at each key's last make (a cache of a twin keys on it)
	std::map<std::uintptr_t, FcBuf> bufs;
	FcDev d;
	// 3. the far cards' sets (farCardsSet), one FcVar a twin (lane VKFLIGHT17): 0 the base, 1 RT, 2 DG
	struct FcVar
	{
		VkDescriptorSetLayout setLayout = VK_NULL_HANDLE;
		VkDescriptorPool pool = VK_NULL_HANDLE;
		VkDescriptorSet set = VK_NULL_HANDLE;  // sets[0]
		std::vector<VkDescriptorSet> sets;     // lane VKFAR2: one a drawn card set (kFcSets)
		VkPipelineLayout pipeLayout = VK_NULL_HANDLE;
		VkShaderModule ps = VK_NULL_HANDLE;
		WwVkPresent::FarSetCounts counts;  // the pixel stage's (the vertex stage's 0 / 32 / 96 / 97 join the layout only)
	};
	FcVar var[3];
	VkShaderModule vs = VK_NULL_HANDLE;  // one vertex stage for the three
	WwVkPresent::FarTwinStat st;
	int features = -1;  // -1 unread; bit 0 textureCompressionBC, bit 1 imageCubeArray (the device enables what is offered)
};

FarCards & farCards()
{
	static FarCards c;
	return c;
}

bool fcFeatures( bool bc, bool cubeArray, std::string & why )
{
	Vk & v = vk();
	FarCards & C = farCards();
	if ( C.features < 0 ) {
		VkPhysicalDeviceFeatures f {};
		if ( v.vkGetPhysicalDeviceFeatures )
			v.vkGetPhysicalDeviceFeatures( v.phys, &f );
		C.features = ( f.textureCompressionBC ? 1 : 0 ) | ( f.imageCubeArray ? 2 : 0 );
	}
	if ( bc && !( C.features & 1 ) ) {
		why = "the present device has no textureCompressionBC (the card sheets' BC formats)";
		return false;
	}
	if ( cubeArray && !( C.features & 2 ) ) {
		why = "the present device has no imageCubeArray (the shadow cubes)";
		return false;
	}
	return true;
}

/* lane VKOBJ4: set around objTexMake's farTwin (vkobjtex.inc): a new twin gets no layout change of its own (no submit, so
 * no drain or idle wait either); GL's semaphore signal at the batch's flush hands it over as GENERAL */
bool fcLayoutByGl = false;

// one image the present device makes and GL imports, sampled only (BC has no attachment use); a cube array is
// cube-compatible with layers = 6 x cubes. GENERAL from the start, as makeShared's. Lane VKOBJ5: type 4 a plain cube
// (6 layers, GL_TEXTURE_CUBE_MAP; the particles' CubeMap)
bool fcMake( Shared & s, const FcFormat & f, GLenum glFmt, int type, int w, int h, int layers, int levels, std::string & why )
{
	Vk & v = vk();
	Gl & g = gl();
	const bool cube = type == 3, plainCube = type == 4;
	VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	if ( f.depth )
		usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;  // GL's shadow cubes are drawn into: the import wants every use
	else if ( !f.block )
		usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	const bool srgbFmt = f.fmt == VK_FORMAT_R8G8B8A8_SRGB || f.fmt == VK_FORMAT_B8G8R8A8_SRGB
		|| f.fmt == VK_FORMAT_BC1_RGB_SRGB_BLOCK || f.fmt == VK_FORMAT_BC1_RGBA_SRGB_BLOCK
		|| f.fmt == VK_FORMAT_BC2_SRGB_BLOCK || f.fmt == VK_FORMAT_BC3_SRGB_BLOCK || f.fmt == VK_FORMAT_BC7_SRGB_BLOCK;
	const VkImageCreateFlags flags = ( cube || plainCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0 )
		| ( srgbFmt ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0 );
	VkImageFormatProperties ip {};
	if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, f.fmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, flags, &ip ) != VK_SUCCESS
		|| ip.maxExtent.width < std::uint32_t( w ) || ip.maxExtent.height < std::uint32_t( h ) || ip.maxArrayLayers < std::uint32_t( layers )
		|| ip.maxMipLevels < std::uint32_t( levels ) ) {
		why = "format " + std::to_string( int( f.fmt ) ) + ( cube ? " (cube array, " : " (" ) + std::to_string( w ) + "x" + std::to_string( h ) + "x"
			+ std::to_string( layers ) + ", " + std::to_string( levels ) + " levels) is not offered by the device";
		return false;
	}
	VkExternalMemoryImageCreateInfo ext { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO };
	ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.pNext = &ext;
	ci.flags = flags;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = f.fmt;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
	ci.mipLevels = std::uint32_t( levels );
	ci.arrayLayers = std::uint32_t( layers );
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = usage;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &s.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (a far-card twin) failed";
		return false;
	}
	VkMemoryRequirements r;
	v.vkGetImageMemoryRequirements( v.dev, s.img, &r );
	VkMemoryDedicatedAllocateInfo ded { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
	ded.image = s.img;
	VkExportMemoryAllocateInfo exp { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
	exp.pNext = &ded;
	exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.pNext = &exp;
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &s.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, s.img, s.mem, 0 ) != VK_SUCCESS ) {
		why = "no exportable device memory for a far-card twin";
		return false;
	}
	s.mb = double( r.size ) / 1048576.0;
	const VkImageAspectFlags aspect = f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	bool laid = fcLayoutByGl;
	if ( !laid && v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = s.img;
		b.subresourceRange = { aspect, 0, std::uint32_t( levels ), 0, std::uint32_t( layers ) };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
		v.vkEndCommandBuffer( cmd );
		laid = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( !laid ) {
		why = "a far-card twin's first layout change failed";
		return false;
	}
	VkMemoryGetWin32HandleInfoKHR mi { VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
	mi.memory = s.mem;
	mi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	HANDLE mh = nullptr;
	if ( v.vkGetMemoryWin32HandleKHR( v.dev, &mi, &mh ) != VK_SUCCESS || !mh ) {
		why = "vkGetMemoryWin32HandleKHR (a far-card twin) failed";
		return false;
	}
	const GLenum target = plainCube ? kFcCube : cube ? kFcCubeArray : layers > 1 || type == 2 ? kTexture2DArray : kTexture2D;
	while ( g.getError() != 0 ) {}
	GLint was = 0;
	g.getIntegerv( plainCube ? kFcBindingCube : cube ? kFcBindingCubeArray : target == kTexture2DArray ? kTexBinding2DArray : kTexBinding2D, &was );
	g.createMemoryObjects( 1, &s.obj );
	const GLint one = 1;
	g.memoryObjectParameteriv( s.obj, kDedicated, &one );
	g.importMemoryWin32Handle( s.obj, GLuint64( r.size ), kHandleOpaqueWin32, mh );
	const GLenum errImport = g.getError();
	CloseHandle( mh );
	g.genTextures( 1, &s.tex );
	g.bindTexture( target, s.tex );
	if ( target == kTexture2D || plainCube )  // a cube's 6 faces: 2D storage on GL_TEXTURE_CUBE_MAP
		g.texStorageMem2D( target, levels, glFmt, w, h, s.obj, 0 );
	else
		g.texStorageMem3D( target, levels, glFmt, w, h, layers, s.obj, 0 );
	g.texParameteri( target, kTexMinFilter, GLint( kNearest ) );
	g.texParameteri( target, kTexMagFilter, GLint( kNearest ) );
	const GLenum errStorage = g.getError();
	g.bindTexture( target, GLuint( was ) );
	if ( errImport || errStorage ) {
		why = "the GL import of a far-card twin failed (GL error at the import " + std::to_string( errImport ) + ", the storage "
			+ std::to_string( errStorage ) + ")";
		return false;
	}
	s.view = imageView( s.img, plainCube ? VK_IMAGE_VIEW_TYPE_CUBE : cube ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY : target == kTexture2DArray ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D,
		f.fmt, aspect, std::uint32_t( levels ), std::uint32_t( layers ) );
	if ( !s.view ) {
		why = "a far-card twin's image view failed";
		return false;
	}
	return true;
}

// Wave 150D.1: pure-Vulkan device-local twin (BC / depth / cube / 2D / 2D_ARRAY, zero Win32 export / GL import)
bool fcMakeNative( Shared & s, const FcFormat & f, int type, int w, int h, int layers, int levels, std::string & why )
{
	Vk & v = vk();
	const bool cube = type == 3, plainCube = type == 4;
	VkImageUsageFlags usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
	if ( f.depth )
		usage |= VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
	else if ( !f.block )
		usage |= VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
	const bool srgbFmt = f.fmt == VK_FORMAT_R8G8B8A8_SRGB || f.fmt == VK_FORMAT_B8G8R8A8_SRGB
		|| f.fmt == VK_FORMAT_BC1_RGB_SRGB_BLOCK || f.fmt == VK_FORMAT_BC1_RGBA_SRGB_BLOCK
		|| f.fmt == VK_FORMAT_BC2_SRGB_BLOCK || f.fmt == VK_FORMAT_BC3_SRGB_BLOCK || f.fmt == VK_FORMAT_BC7_SRGB_BLOCK;
	const VkImageCreateFlags flags = ( cube || plainCube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0 )
		| ( srgbFmt ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0 );
	VkImageFormatProperties ip {};
	if ( v.vkGetPhysicalDeviceImageFormatProperties( v.phys, f.fmt, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, flags, &ip ) != VK_SUCCESS
		|| ip.maxExtent.width < std::uint32_t( w ) || ip.maxExtent.height < std::uint32_t( h ) || ip.maxArrayLayers < std::uint32_t( layers )
		|| ip.maxMipLevels < std::uint32_t( levels ) ) {
		why = "format " + std::to_string( int( f.fmt ) ) + " (native twin " + std::to_string( w ) + "x" + std::to_string( h ) + "x"
			+ std::to_string( layers ) + ", " + std::to_string( levels ) + " levels) is not offered by the device";
		return false;
	}
	VkImageCreateInfo ci { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
	ci.flags = flags;
	ci.imageType = VK_IMAGE_TYPE_2D;
	ci.format = f.fmt;
	ci.extent = { std::uint32_t( w ), std::uint32_t( h ), 1 };
	ci.mipLevels = std::uint32_t( levels );
	ci.arrayLayers = std::uint32_t( layers );
	ci.samples = VK_SAMPLE_COUNT_1_BIT;
	ci.tiling = VK_IMAGE_TILING_OPTIMAL;
	ci.usage = usage;
	if ( v.vkCreateImage( v.dev, &ci, nullptr, &s.img ) != VK_SUCCESS ) {
		why = "vkCreateImage (native far twin) failed";
		return false;
	}
	VkMemoryRequirements r {};
	v.vkGetImageMemoryRequirements( v.dev, s.img, &r );
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &s.mem ) != VK_SUCCESS
		|| v.vkBindImageMemory( v.dev, s.img, s.mem, 0 ) != VK_SUCCESS ) {
		why = "no device memory for a native far twin";
		return false;
	}
	s.mb = double( r.size ) / 1048576.0;
	const VkImageAspectFlags aspect = f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	bool laid = false;
	if ( v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkImageMemoryBarrier b { VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER };
		b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
		b.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = s.img;
		b.subresourceRange = { aspect, 0, std::uint32_t( levels ), 0, std::uint32_t( layers ) };
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &b );
		v.vkEndCommandBuffer( cmd );
		laid = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( !laid ) {
		why = "a native far twin's first layout change failed";
		return false;
	}
	const VkImageViewType vt = plainCube ? VK_IMAGE_VIEW_TYPE_CUBE : cube ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY
		: ( layers > 1 || type == 2 ) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
	s.view = imageView( s.img, vt, f.fmt, aspect, std::uint32_t( levels ), std::uint32_t( layers ) );
	if ( !s.view ) {
		why = "a native far twin's image view failed";
		return false;
	}
	return true;
}

const FcBuf * farTexelBufFind( std::uintptr_t key )
{
	const auto & m = farCards().bufs;
	auto it = m.find( key );
	return it != m.end() && it->second.buf && it->second.view ? &it->second : nullptr;
}

const Shared * farTwinFind( std::uintptr_t key )
{
	auto & m = farCards().twins;
	auto it = m.find( key );
	return it == m.end() ? nullptr : &it->second;
}

// Wave 150B.3: per-key GL swizzle cache for farTwin views (identity = {GL_RED, GL_GREEN, GL_BLUE, GL_ALPHA})
std::map<std::uintptr_t, std::array<int, 4>> & farTwinSwzMap()
{
	static std::map<std::uintptr_t, std::array<int, 4>> m;
	return m;
}

bool farTwinSwizzle( std::uintptr_t key, const int swz[4], std::string & why )
{
	auto toVk = []( int s ) -> VkComponentSwizzle {
		return s == 0x1903 ? VK_COMPONENT_SWIZZLE_R : s == 0x1904 ? VK_COMPONENT_SWIZZLE_G
			: s == 0x1905 ? VK_COMPONENT_SWIZZLE_B : s == 0x1906 ? VK_COMPONENT_SWIZZLE_A
			: s == 0 ? VK_COMPONENT_SWIZZLE_ZERO : s == 1 ? VK_COMPONENT_SWIZZLE_ONE
			: VK_COMPONENT_SWIZZLE_MAX_ENUM;
	};
	const VkComponentSwizzle c[4] = { toVk( swz[0] ), toVk( swz[1] ), toVk( swz[2] ), toVk( swz[3] ) };
	if ( c[0] == VK_COMPONENT_SWIZZLE_MAX_ENUM || c[1] == VK_COMPONENT_SWIZZLE_MAX_ENUM
		|| c[2] == VK_COMPONENT_SWIZZLE_MAX_ENUM || c[3] == VK_COMPONENT_SWIZZLE_MAX_ENUM ) {
		why = "unknown GL cube swizzle";
		return false;
	}
	const std::array<int, 4> want = { swz[0], swz[1], swz[2], swz[3] };
	const std::array<int, 4> ident = { 0x1903, 0x1904, 0x1905, 0x1906 };
	auto & sm = farTwinSwzMap();
	auto sit = sm.find( key );
	const std::array<int, 4> cur = sit == sm.end() ? ident : sit->second;
	if ( cur == want )
		return true;
	auto & m = farCards().twins;
	auto it = m.find( key );
	if ( it == m.end() || !it->second.img ) {
		why = "cube twin missing for swizzle";
		return false;
	}
	Vk & v = vk();
	drain();
	v.vkDeviceWaitIdle( v.dev );
	Shared & s = it->second;
	const VkImageViewType vt = s.type == 4 ? VK_IMAGE_VIEW_TYPE_CUBE
		: s.type == 3 ? VK_IMAGE_VIEW_TYPE_CUBE_ARRAY
		: ( s.d > 1 || s.type == 2 ) ? VK_IMAGE_VIEW_TYPE_2D_ARRAY : VK_IMAGE_VIEW_TYPE_2D;
	VkImageViewCreateInfo vi { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
	vi.image = s.img;
	vi.viewType = vt;
	vi.format = s.fmt;
	vi.components = { c[0], c[1], c[2], c[3] };
	vi.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, std::uint32_t( s.levels ), 0, std::uint32_t( s.d ) };
	VkImageView nv = VK_NULL_HANDLE;
	if ( v.vkCreateImageView( v.dev, &vi, nullptr, &nv ) != VK_SUCCESS || !nv ) {
		why = "vkCreateImageView (swizzled cube twin) failed";
		return false;
	}
	if ( s.view )
		v.vkDestroyImageView( v.dev, s.view, nullptr );
	s.view = nv;
	sm[key] = want;
	return true;
}

// lane VKGROUND5: a GL name that is a twin of this context (the far ground's page pools), read in place as farSharedOf's are
const Shared * farTwinOfTex( unsigned tex )
{
	if ( !tex )
		return nullptr;
	for ( const auto & s : farCards().twins )
		if ( s.second.tex == tex && s.second.glCtx == gl().ctx && s.second.view )
			return &s.second;
	return nullptr;
}

constexpr GLenum kFcTexBuffer = 0x8C2A, kFcBindingTexBuffer = 0x8C2C, kFcRgba32f = 0x8814, kFcRgba32i = 0x8D82, kFcRgba32ui = 0x8D70,
	kFcR32i = 0x8235, kFcRg8 = 0x822B, kFcRg32f = 0x8230;  // lane VKBUF1: RG32F (ReSTIR's ratio, cellRestir)

VkFormat fcTexelFormat( GLenum f )
{
	// lane VKFAR2: R32I (the cell lights' cluster) and RG8 (the far objects' AO / sky stream) beside the 16-byte ones
	return f == kFcRgba32f ? VK_FORMAT_R32G32B32A32_SFLOAT : f == kFcRgba32i ? VK_FORMAT_R32G32B32A32_SINT
		: f == kFcRgba32ui ? VK_FORMAT_R32G32B32A32_UINT : f == kFcR32i ? VK_FORMAT_R32_SINT : f == kFcRg8 ? VK_FORMAT_R8G8_UNORM
		: f == kFcRg32f ? VK_FORMAT_R32G32_SFLOAT : VK_FORMAT_UNDEFINED;  // lane VKFAR11: RG32F, the ReSTIR ratio / depth
}

std::size_t fcTexelBytes( GLenum f )
{
	return f == kFcR32i ? 4u : f == kFcRg8 ? 2u : f == kFcRg32f ? 8u : 16u;
}

bool fcDevNative( std::string & why )
{
	Vk & v = vk();
	FcDev & d = farCards().d;
	if ( d.dev != v.dev ) {
		d = FcDev();
		d.vkCreateBufferView = reinterpret_cast<PFN_vkCreateBufferView>( v.vkGetDeviceProcAddr( v.dev, "vkCreateBufferView" ) );
		d.vkDestroyBufferView = reinterpret_cast<PFN_vkDestroyBufferView>( v.vkGetDeviceProcAddr( v.dev, "vkDestroyBufferView" ) );
		d.vkCmdCopyBuffer = reinterpret_cast<PFN_vkCmdCopyBuffer>( v.vkGetDeviceProcAddr( v.dev, "vkCmdCopyBuffer" ) );
		VkPhysicalDeviceProperties2 p { VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2 };
		v.vkGetPhysicalDeviceProperties2( v.phys, &p );
		d.maxTexels = p.properties.limits.maxTexelBufferElements;
		d.dev = v.dev;
	}
	if ( !d.vkCreateBufferView || !d.vkDestroyBufferView || !d.vkCmdCopyBuffer ) {
		why = "the present device has no buffer views / buffer copies";
		return false;
	}
	return true;
}

bool fcDev( std::string & why )
{
	if ( !fcDevNative( why ) )
		return false;
	FcDev & d = farCards().d;
	void * ctx = reinterpret_cast<void *>( wglGetCurrentContext() );
	if ( ctx && d.glCtx != ctx ) {
		auto ld = []( auto & p, const char * n ) { p = reinterpret_cast<std::remove_reference_t<decltype( p )>>( wglGetProcAddress( n ) ); };
		ld( d.genBuffers, "glGenBuffers" );
		ld( d.deleteBuffers, "glDeleteBuffers" );
		ld( d.bindBuffer, "glBindBuffer" );
		ld( d.bufferStorageMem, "glBufferStorageMemEXT" );
		ld( d.texBuffer, "glTexBuffer" );
		d.glCtx = ctx;
	}
	if ( !d.genBuffers || !d.deleteBuffers || !d.bindBuffer || !d.bufferStorageMem || !d.texBuffer ) {
		why = "GL has no glBufferStorageMemEXT / glTexBuffer in this context";
		return false;
	}
	return true;
}

// the caller drained the worker and waited the device idle
void fcBufFree( FcBuf & b, bool glAlive )
{
	Vk & v = vk();
	FcDev & d = farCards().d;
	if ( glAlive && b.glCtx && b.glCtx == gl().ctx ) {
		if ( b.glTex )
			gl().deleteTextures( 1, &b.glTex );
		if ( b.glBuf && d.deleteBuffers )
			d.deleteBuffers( 1, &b.glBuf );
		if ( b.obj )
			gl().deleteMemoryObjects( 1, &b.obj );
	}
	if ( b.mapped && b.mem ) {
		v.vkUnmapMemory( v.dev, b.mem );
		b.mapped = nullptr;
	}
	if ( b.view && d.vkDestroyBufferView )
		d.vkDestroyBufferView( v.dev, b.view, nullptr );
	if ( b.buf )
		v.vkDestroyBuffer( v.dev, b.buf, nullptr );
	if ( b.mem )
		v.vkFreeMemory( v.dev, b.mem, nullptr );
	b = FcBuf();
}

bool fcBufMake( FcBuf & b, GLenum glFmt, VkFormat fmt, VkDeviceSize bytes, std::string & why )
{
	Vk & v = vk();
	Gl & g = gl();
	FcDev & d = farCards().d;
	VkFormatProperties fp {};
	v.vkGetPhysicalDeviceFormatProperties( v.phys, fmt, &fp );
	if ( !( fp.bufferFeatures & VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT ) ) {
		why = "format " + std::to_string( int( fmt ) ) + " is no uniform texel buffer on the present device";
		return false;
	}
	if ( bytes / fcTexelBytes( glFmt ) > d.maxTexels ) {
		why = std::to_string( bytes / fcTexelBytes( glFmt ) ) + " texels, the device's texel buffers hold " + std::to_string( d.maxTexels );
		return false;
	}
	VkExternalMemoryBufferCreateInfo ext { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO };
	ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkBufferCreateInfo ci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	ci.pNext = &ext;
	ci.size = bytes;
	ci.usage = VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if ( v.vkCreateBuffer( v.dev, &ci, nullptr, &b.buf ) != VK_SUCCESS ) {
		why = "vkCreateBuffer (a far-card texel buffer) failed";
		return false;
	}
	VkMemoryRequirements r;
	v.vkGetBufferMemoryRequirements( v.dev, b.buf, &r );
	VkMemoryDedicatedAllocateInfo ded { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO };
	ded.buffer = b.buf;
	VkExportMemoryAllocateInfo exp { VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO };
	exp.pNext = &ded;
	exp.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.pNext = &exp;
	ai.allocationSize = r.size;
	ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &b.mem ) != VK_SUCCESS
		|| v.vkBindBufferMemory( v.dev, b.buf, b.mem, 0 ) != VK_SUCCESS ) {
		why = "no exportable device memory for a far-card texel buffer";
		return false;
	}
	b.bytes = bytes;
	b.mb = double( r.size ) / 1048576.0;
	VkBufferViewCreateInfo vi { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
	vi.buffer = b.buf;
	vi.format = fmt;
	vi.range = VK_WHOLE_SIZE;
	if ( d.vkCreateBufferView( v.dev, &vi, nullptr, &b.view ) != VK_SUCCESS ) {
		why = "vkCreateBufferView (a far-card texel buffer) failed";
		return false;
	}
	VkMemoryGetWin32HandleInfoKHR mi { VK_STRUCTURE_TYPE_MEMORY_GET_WIN32_HANDLE_INFO_KHR };
	mi.memory = b.mem;
	mi.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_WIN32_BIT;
	HANDLE mh = nullptr;
	if ( v.vkGetMemoryWin32HandleKHR( v.dev, &mi, &mh ) != VK_SUCCESS || !mh ) {
		why = "vkGetMemoryWin32HandleKHR (a far-card texel buffer) failed";
		return false;
	}
	while ( g.getError() != 0 ) {}
	GLint wasBuf = 0, wasTex = 0;
	g.getIntegerv( kFcTexBuffer, &wasBuf );  // GL_TEXTURE_BUFFER_BINDING has the target's value
	g.getIntegerv( kFcBindingTexBuffer, &wasTex );
	g.createMemoryObjects( 1, &b.obj );
	const GLint one = 1;
	g.memoryObjectParameteriv( b.obj, kDedicated, &one );
	g.importMemoryWin32Handle( b.obj, GLuint64( r.size ), kHandleOpaqueWin32, mh );
	const GLenum errImport = g.getError();
	CloseHandle( mh );
	d.genBuffers( 1, &b.glBuf );
	d.bindBuffer( kFcTexBuffer, b.glBuf );
	d.bufferStorageMem( kFcTexBuffer, std::intptr_t( bytes ), b.obj, 0 );
	g.genTextures( 1, &b.glTex );
	g.bindTexture( kFcTexBuffer, b.glTex );
	d.texBuffer( kFcTexBuffer, glFmt, b.glBuf );
	const GLenum errStorage = g.getError();
	g.bindTexture( kFcTexBuffer, GLuint( wasTex ) );
	d.bindBuffer( kFcTexBuffer, GLuint( wasBuf ) );
	if ( errImport || errStorage ) {
		why = "the GL import of a far-card texel buffer failed (GL error at the import " + std::to_string( errImport ) + ", the storage "
			+ std::to_string( errStorage ) + ")";
		return false;
	}
	b.glFmt = glFmt;
	b.glCtx = g.ctx;
	return true;
}

// Wave 150D.1: pure-Vulkan device-local texel buffer + VkBufferView (zero GL interop)
bool fcBufMakeNative( FcBuf & b, GLenum glFmt, VkFormat fmt, VkDeviceSize bytes, std::string & why )
{
	Vk & v = vk();
	FcDev & d = farCards().d;
	VkFormatProperties fp {};
	v.vkGetPhysicalDeviceFormatProperties( v.phys, fmt, &fp );
	if ( !( fp.bufferFeatures & VK_FORMAT_FEATURE_UNIFORM_TEXEL_BUFFER_BIT ) ) {
		why = "format " + std::to_string( int( fmt ) ) + " is no uniform texel buffer on the present device";
		return false;
	}
	if ( bytes / fcTexelBytes( glFmt ) > d.maxTexels ) {
		why = std::to_string( bytes / fcTexelBytes( glFmt ) ) + " texels, the device's texel buffers hold " + std::to_string( d.maxTexels );
		return false;
	}
	VkBufferCreateInfo ci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	ci.size = bytes;
	ci.usage = VK_BUFFER_USAGE_UNIFORM_TEXEL_BUFFER_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT
		| VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	if ( v.vkCreateBuffer( v.dev, &ci, nullptr, &b.buf ) != VK_SUCCESS ) {
		why = "vkCreateBuffer (native texel buffer) failed";
		return false;
	}
	VkMemoryRequirements r {};
	v.vkGetBufferMemoryRequirements( v.dev, b.buf, &r );
	VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
	ai.allocationSize = r.size;
	// Wave 151B: <= 8 MB native texel buffers use persistently mapped HOST_COHERENT (preferring ReBAR DEVICE_LOCAL|HOST_VISIBLE)
	// so farTexelBufferUploadNative is a direct memcpy with 0 staging alloc, 0 drain(), and 0 oneShot() stall!
	bool wantMapped = false;
	if ( bytes <= VkDeviceSize( 8u * 1024u * 1024u ) ) {
		ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT | VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		if ( ai.memoryTypeIndex == UINT32_MAX )
			ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		wantMapped = ( ai.memoryTypeIndex != UINT32_MAX );
	}
	if ( !wantMapped )
		ai.memoryTypeIndex = memType( r.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT );
	if ( ai.memoryTypeIndex == UINT32_MAX || v.vkAllocateMemory( v.dev, &ai, nullptr, &b.mem ) != VK_SUCCESS
		|| v.vkBindBufferMemory( v.dev, b.buf, b.mem, 0 ) != VK_SUCCESS ) {
		why = "no device memory for a native texel buffer";
		return false;
	}
	if ( wantMapped ) {
		void * p = nullptr;
		if ( v.vkMapMemory( v.dev, b.mem, 0, VK_WHOLE_SIZE, 0, &p ) == VK_SUCCESS && p )
			b.mapped = static_cast<std::uint8_t *>( p );
	}
	b.bytes = bytes;
	b.mb = double( r.size ) / 1048576.0;
	VkBufferViewCreateInfo vi { VK_STRUCTURE_TYPE_BUFFER_VIEW_CREATE_INFO };
	vi.buffer = b.buf;
	vi.format = fmt;
	vi.range = VK_WHOLE_SIZE;
	if ( d.vkCreateBufferView( v.dev, &vi, nullptr, &b.view ) != VK_SUCCESS ) {
		why = "vkCreateBufferView (native texel buffer) failed";
		return false;
	}
	b.glFmt = glFmt;
	b.glCtx = nullptr;
	b.glBuf = 0;
	b.glTex = 0;
	b.obj = 0;
	return true;
}

// the caller drained the worker and waited the device idle
void fcSetFree()
{
	Vk & v = vk();
	FarCards & C = farCards();
	if ( C.vs )
		v.vkDestroyShaderModule( v.dev, C.vs, nullptr );
	C.vs = VK_NULL_HANDLE;
	for ( FarCards::FcVar & P : C.var ) {
		if ( P.ps )
			v.vkDestroyShaderModule( v.dev, P.ps, nullptr );
		if ( P.pipeLayout )
			v.vkDestroyPipelineLayout( v.dev, P.pipeLayout, nullptr );
		if ( P.pool )
			v.vkDestroyDescriptorPool( v.dev, P.pool, nullptr );  // frees the sets
		if ( P.setLayout )
			v.vkDestroyDescriptorSetLayout( v.dev, P.setLayout, nullptr );
		P = FarCards::FcVar();
	}
}
}  // namespace

namespace WwVkPresent
{
bool farTwin( std::uintptr_t key, int type, int w, int h, int layers, unsigned glFmt, unsigned & tex, std::string & why, int levels )
{
	Gl & g = gl();
	Vk & v = vk();
	FarCards & C = farCards();
	tex = 0;
	auto fail = [&]( const std::string & r ) {
		why = r;
		C.st.fails++;
		C.st.failWhy = r;
		return false;
	};
	if ( !v.ok || !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) )
		return fail( "the present device or GL's entry points are not ready in this context" );
	if ( !g.texStorageMem3D && type != 0 && type != 4 )
		return fail( "no glTexStorageMem3DEXT (a 2D array / cube array twin)" );
	if ( w < 1 || h < 1 || ( type != 0 && type != 2 && type != 3 && type != 4 ) || ( type == 3 && ( layers < 6 || layers % 6 ) )
		|| ( type == 4 && ( layers != 6 || w != h ) ) )
		return fail( "a far-card twin of size " + std::to_string( w ) + "x" + std::to_string( h ) + "x" + std::to_string( layers ) + " type "
			+ std::to_string( type ) );
	const FcFormat f = fcFormat( GLenum( glFmt ) );
	if ( f.fmt == VK_FORMAT_UNDEFINED )
		return fail( "GL format " + std::to_string( glFmt ) + " has no far-card twin" );
	if ( !fcFeatures( f.block != 0, type == 3, why ) )
		return fail( why );
	layers = type == 0 ? 1 : std::max( layers, 1 );
	levels = f.depth ? 1 : std::max( levels, 1 );
	auto it = C.twins.find( key );
	if ( it != C.twins.end() ) {
		const Shared & s = it->second;
		if ( s.glCtx == g.ctx && s.type == type && s.w == w && s.h == h && s.d == layers && s.glFmt == glFmt && s.levels == levels ) {
			tex = s.tex;
			return true;
		}
	}
	if ( !fcLayoutByGl || it != C.twins.end() ) {
		drain();
		v.vkDeviceWaitIdle( v.dev );
	}
	if ( it != C.twins.end() ) {
		C.st.mb -= it->second.mb;
		sharedFree( it->second, it->second.glCtx == g.ctx );
		C.twins.erase( it );
		farTwinSwzMap().erase( key );
		C.st.dropped++;
	}
	Shared s;
	if ( !fcMake( s, f, GLenum( glFmt ), type, w, h, layers, levels, why ) ) {
		sharedFree( s, true );
		return fail( why );
	}
	s.glCtx = g.ctx;
	s.type = type;
	s.w = w;
	s.h = h;
	s.d = layers;
	s.levels = levels;
	s.glFmt = GLenum( glFmt );
	s.fmt = f.fmt;
	C.st.made++;
	C.st.mb += s.mb;
	tex = s.tex;
	C.twins[key] = s;
	C.twinGen[key] = ++sharedGen();  // lane VKFAR4: what is kept of a twin (fcSheet's copy, the zero cube's clear) keys on it
	return true;
}

bool farTwinNative( std::uintptr_t key, int type, int w, int h, int layers, unsigned glFmt, std::string & why, int levels )
{
	Vk & v = vk();
	FarCards & C = farCards();
	auto fail = [&]( const std::string & r ) {
		why = r;
		C.st.fails++;
		C.st.failWhy = r;
		return false;
	};
	if ( !v.ok )
		return fail( "the present device is not ready (native far twin)" );
	if ( w < 1 || h < 1 || ( type != 0 && type != 2 && type != 3 && type != 4 ) || ( type == 3 && ( layers < 6 || layers % 6 ) )
		|| ( type == 4 && ( layers != 6 || w != h ) ) )
		return fail( "a native far twin of size " + std::to_string( w ) + "x" + std::to_string( h ) + "x" + std::to_string( layers ) + " type "
			+ std::to_string( type ) );
	const FcFormat f = fcFormat( GLenum( glFmt ) );
	if ( f.fmt == VK_FORMAT_UNDEFINED )
		return fail( "GL format " + std::to_string( glFmt ) + " has no native far twin" );
	if ( !fcFeatures( f.block != 0, type == 3, why ) )
		return fail( why );
	layers = type == 0 ? 1 : std::max( layers, 1 );
	levels = f.depth ? 1 : std::max( levels, 1 );
	auto it = C.twins.find( key );
	if ( it != C.twins.end() ) {
		const Shared & s = it->second;
		if ( s.glCtx == nullptr && s.tex == 0 && s.type == type && s.w == w && s.h == h && s.d == layers && s.glFmt == glFmt && s.levels == levels )
			return true;
	}
	// Wave 303: Only stall/drain when replacing an existing twin, never on brand-new key inserts
	if ( it != C.twins.end() ) {
		drain();
		v.vkDeviceWaitIdle( v.dev );
		C.st.mb -= it->second.mb;
		sharedFree( it->second, !view().native && gl().ok && it->second.glCtx && it->second.glCtx == gl().ctx );
		C.twins.erase( it );
		farTwinSwzMap().erase( key );
		C.st.dropped++;
	}
	Shared s;
	if ( !fcMakeNative( s, f, type, w, h, layers, levels, why ) ) {
		sharedFree( s, false );
		return fail( why );
	}
	s.glCtx = nullptr;
	s.tex = 0;
	s.type = type;
	s.w = w;
	s.h = h;
	s.d = layers;
	s.levels = levels;
	s.glFmt = GLenum( glFmt );
	s.fmt = f.fmt;
	C.st.made++;
	C.st.mb += s.mb;
	C.twins[key] = s;
	C.twinGen[key] = ++sharedGen();
	return true;
}

bool farTwinUploadNative( std::uintptr_t key, int level, int layer, const void * data, std::size_t bytes, std::string & why )
{
	Vk & v = vk();
	const Shared * s = farTwinFind( key );
	if ( !v.ok || !s || !s->img ) {
		why = "no native far twin of that key";
		return false;
	}
	if ( !data || !bytes || level < 0 || level >= s->levels || layer < 0 || layer >= s->d ) {
		why = "invalid level/layer/data for farTwinUploadNative";
		return false;
	}
	const FcFormat f = fcFormat( s->glFmt );
	const int lw = std::max( s->w >> level, 1 ), lh = std::max( s->h >> level, 1 );
	const VkDeviceSize need = fcLayerBytes( f, lw, lh );
	if ( bytes < std::size_t( need ) ) {
		why = "farTwinUploadNative: short buffer (" + std::to_string( bytes ) + " < " + std::to_string( std::uint64_t( need ) ) + ")";
		return false;
	}
	drain();
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = need;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, buf, mem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, mem, 0, need, 0, &p ) == VK_SUCCESS && p != nullptr;
		if ( ok ) {
			std::memcpy( p, data, std::size_t( need ) );
			v.vkUnmapMemory( v.dev, mem );
		}
	}
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	ok = ok && v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS;
	if ( ok ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		VkBufferImageCopy c {};
		c.imageSubresource = { VkImageAspectFlags( f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT ), std::uint32_t( level ),
			std::uint32_t( layer ), 1 };
		c.imageExtent = { std::uint32_t( lw ), std::uint32_t( lh ), 1 };
		v.vkCmdCopyBufferToImage( cmd, buf, s->img, VK_IMAGE_LAYOUT_GENERAL, 1, &c );
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		v.vkEndCommandBuffer( cmd );
		ok = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( buf )
		v.vkDestroyBuffer( v.dev, buf, nullptr );
	if ( mem )
		v.vkFreeMemory( v.dev, mem, nullptr );
	if ( !ok )
		why = "farTwinUploadNative failed";
	return ok;
}

bool farTwinUploadMipsNative( std::uintptr_t key, int layer, const void * const * mipData, const std::size_t * mipBytes,
	int mipCount, std::string & why )
{
	Vk & v = vk();
	const Shared * s = farTwinFind( key );
	if ( !v.ok || !s || !s->img ) {
		why = "no native far twin of that key";
		return false;
	}
	if ( !mipData || !mipBytes || mipCount < 1 || mipCount > s->levels || layer < 0 || layer >= s->d ) {
		why = "invalid mipCount/layer/data for farTwinUploadMipsNative";
		return false;
	}
	const FcFormat f = fcFormat( s->glFmt );
	std::vector<VkDeviceSize> offs( std::size_t( mipCount ), 0 );
	std::vector<VkDeviceSize> needs( std::size_t( mipCount ), 0 );
	VkDeviceSize total = 0;
	for ( int lv = 0; lv < mipCount; lv++ ) {
		const int lw = std::max( s->w >> lv, 1 ), lh = std::max( s->h >> lv, 1 );
		const VkDeviceSize need = fcLayerBytes( f, lw, lh );
		if ( !mipData[lv] || mipBytes[lv] < std::size_t( need ) ) {
			why = "farTwinUploadMipsNative: short buffer at mip " + std::to_string( lv );
			return false;
		}
		total = ( total + 15u ) & ~VkDeviceSize( 15u );
		offs[lv] = total;
		needs[lv] = need;
		total += need;
	}
	drain();
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = total;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, buf, mem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, mem, 0, total, 0, &p ) == VK_SUCCESS && p != nullptr;
		if ( ok ) {
			auto * dst = static_cast<std::uint8_t *>( p );
			for ( int lv = 0; lv < mipCount; lv++ )
				std::memcpy( dst + offs[lv], mipData[lv], std::size_t( needs[lv] ) );
			v.vkUnmapMemory( v.dev, mem );
		}
	}
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	ok = ok && v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS;
	if ( ok ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		std::vector<VkBufferImageCopy> copies( static_cast<std::size_t>( mipCount ) );
		for ( int lv = 0; lv < mipCount; lv++ ) {
			const int lw = std::max( s->w >> lv, 1 ), lh = std::max( s->h >> lv, 1 );
			VkBufferImageCopy & c = copies[lv];
			c = VkBufferImageCopy {};
			c.bufferOffset = offs[lv];
			c.imageSubresource = { VkImageAspectFlags( f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT ),
				std::uint32_t( lv ), std::uint32_t( layer ), 1 };
			c.imageExtent = { std::uint32_t( lw ), std::uint32_t( lh ), 1 };
		}
		v.vkCmdCopyBufferToImage( cmd, buf, s->img, VK_IMAGE_LAYOUT_GENERAL, std::uint32_t( copies.size() ), copies.data() );
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		v.vkEndCommandBuffer( cmd );
		ok = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( buf )
		v.vkDestroyBuffer( v.dev, buf, nullptr );
	if ( mem )
		v.vkFreeMemory( v.dev, mem, nullptr );
	if ( !ok )
		why = "farTwinUploadMipsNative failed";
	return ok;
}

void farTwinDrop( std::uintptr_t key )
{
	FarCards & C = farCards();
	auto it = C.twins.find( key );
	if ( it == C.twins.end() )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	C.st.mb -= it->second.mb;
	C.st.dropped++;
	sharedFree( it->second, !view().native && gl().ok && it->second.glCtx && it->second.glCtx == gl().ctx );
	C.twins.erase( it );
	farTwinSwzMap().erase( key );
	sharedGen()++;
}

bool farTwinIs( std::uintptr_t key, unsigned tex )
{
	const Shared * s = farTwinFind( key );
	if ( !s || !s->view )
		return false;
	return view().native ? ( s->glCtx == nullptr ) : ( tex != 0 && s->tex == tex );
}

// one level of one layer as the present device sees it (the gates compare it with what GL wrote; GL finished first)
bool farTwinRead( std::uintptr_t key, int level, int layer, std::vector<std::uint8_t> & out, std::string & why )
{
	Vk & v = vk();
	const Shared * s = farTwinFind( key );
	if ( !s || !s->img ) {
		why = "no far-card twin of that key";
		return false;
	}
	const FcFormat f = fcFormat( s->glFmt );
	const int lw = std::max( s->w >> level, 1 ), lh = std::max( s->h >> level, 1 );
	const VkDeviceSize bytes = fcLayerBytes( f, lw, lh );
	drain();
	v.vkDeviceWaitIdle( v.dev );
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = bytes;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br;
		v.vkGetBufferMemoryRequirements( v.dev, buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, buf, mem, 0 ) == VK_SUCCESS;
	}
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	ok = ok && v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS;
	if ( ok ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkBufferImageCopy c {};
		c.imageSubresource = { VkImageAspectFlags( f.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT ), std::uint32_t( level ),
			std::uint32_t( layer ), 1 };
		c.imageExtent = { std::uint32_t( lw ), std::uint32_t( lh ), 1 };
		v.vkCmdCopyImageToBuffer( cmd, s->img, VK_IMAGE_LAYOUT_GENERAL, buf, 1, &c );
		v.vkEndCommandBuffer( cmd );
		ok = oneShot( cmd, fence );
	}
	if ( ok ) {
		void * p = nullptr;
		ok = v.vkMapMemory( v.dev, mem, 0, bytes, 0, &p ) == VK_SUCCESS;
		if ( ok ) {
			out.assign( static_cast<const std::uint8_t *>( p ), static_cast<const std::uint8_t *>( p ) + bytes );
			v.vkUnmapMemory( v.dev, mem );
		}
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( buf )
		v.vkDestroyBuffer( v.dev, buf, nullptr );
	if ( mem )
		v.vkFreeMemory( v.dev, mem, nullptr );
	if ( !ok )
		why = "the far-card twin's read back failed";
	return ok;
}

FarTwinStat farTwinStat()
{
	return farCards().st;
}

// shutdown(): the twins go with the view (GL alive: its names and memory objects too)
void farCardsFree( bool glAlive )
{
	FarCards & C = farCards();
	if ( C.twins.empty() && C.bufs.empty() && !C.vs && !C.var[0].setLayout && !C.var[1].setLayout && !C.var[2].setLayout )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	for ( auto & kv : C.twins )
		sharedFree( kv.second, glAlive && kv.second.glCtx == gl().ctx );
	for ( auto & kv : C.bufs )
		fcBufFree( kv.second, glAlive );
	fcSetFree();
	C.twins.clear();
	farTwinSwzMap().clear();
	C.bufs.clear();
	C.d = FcDev();
	C.st.mb = 0.0;
}

bool farTexelBuffer( std::uintptr_t key, unsigned glFmt, std::size_t bytes, unsigned & glBuf, unsigned & glTex, std::string & why )
{
	Gl & g = gl();
	Vk & v = vk();
	FarCards & C = farCards();
	glBuf = glTex = 0;
	auto fail = [&]( const std::string & r ) {
		why = r;
		C.st.fails++;
		C.st.failWhy = r;
		return false;
	};
	if ( !v.ok || !g.ok || g.ctx != reinterpret_cast<void *>( wglGetCurrentContext() ) )
		return fail( "the present device or GL's entry points are not ready in this context" );
	const VkFormat fmt = fcTexelFormat( GLenum( glFmt ) );
	if ( fmt == VK_FORMAT_UNDEFINED )
		return fail( "GL format " + std::to_string( glFmt ) + " has no far-card texel buffer (RGBA32F / RGBA32I / RGBA32UI / R32I / RG8 / RG32F)" );
	const std::size_t tb = fcTexelBytes( GLenum( glFmt ) );
	if ( bytes < tb || bytes % tb )
		return fail( "a far-card texel buffer of " + std::to_string( bytes ) + " bytes (whole " + std::to_string( tb ) + "-byte texels)" );
	if ( !fcDev( why ) )
		return fail( why );
	auto it = C.bufs.find( key );
	if ( it != C.bufs.end() && it->second.glCtx == g.ctx && it->second.glFmt == glFmt && it->second.bytes == bytes ) {
		glBuf = it->second.glBuf;
		glTex = it->second.glTex;
		return true;
	}
	drain();
	v.vkDeviceWaitIdle( v.dev );
	if ( it != C.bufs.end() ) {
		C.st.mb -= it->second.mb;
		fcBufFree( it->second, true );
		C.bufs.erase( it );
		C.st.dropped++;
	}
	FcBuf b;
	if ( !fcBufMake( b, GLenum( glFmt ), fmt, VkDeviceSize( bytes ), why ) ) {
		fcBufFree( b, true );
		return fail( why );
	}
	C.st.made++;
	C.st.mb += b.mb;
	glBuf = b.glBuf;
	glTex = b.glTex;
	C.bufs[key] = b;
	return true;
}

bool farTexelBufferNative( std::uintptr_t key, unsigned glFmt, std::size_t bytes, std::string & why )
{
	Vk & v = vk();
	FarCards & C = farCards();
	auto fail = [&]( const std::string & r ) {
		why = r;
		C.st.fails++;
		C.st.failWhy = r;
		return false;
	};
	if ( !v.ok )
		return fail( "the present device is not ready (native texel buffer)" );
	const VkFormat fmt = fcTexelFormat( GLenum( glFmt ) );
	if ( fmt == VK_FORMAT_UNDEFINED )
		return fail( "GL format " + std::to_string( glFmt ) + " has no native texel buffer" );
	const std::size_t tb = fcTexelBytes( GLenum( glFmt ) );
	if ( bytes < tb || bytes % tb )
		return fail( "a native texel buffer of " + std::to_string( bytes ) + " bytes (whole " + std::to_string( tb ) + "-byte texels)" );
	if ( !fcDevNative( why ) )
		return fail( why );
	auto it = C.bufs.find( key );
	if ( it != C.bufs.end() && it->second.glCtx == nullptr && it->second.glBuf == 0 && it->second.glFmt == glFmt && it->second.bytes == bytes )
		return true;
	drain();
	v.vkDeviceWaitIdle( v.dev );
	if ( it != C.bufs.end() ) {
		C.st.mb -= it->second.mb;
		fcBufFree( it->second, !view().native && gl().ok );
		C.bufs.erase( it );
		C.st.dropped++;
	}
	FcBuf b;
	if ( !fcBufMakeNative( b, GLenum( glFmt ), fmt, VkDeviceSize( bytes ), why ) ) {
		fcBufFree( b, false );
		return fail( why );
	}
	C.st.made++;
	C.st.mb += b.mb;
	C.bufs[key] = b;
	sharedGen()++;
	return true;
}

bool farTexelBufferUploadNative( std::uintptr_t key, const void * data, std::size_t bytes, std::size_t dstOffset, std::string & why )
{
	Vk & v = vk();
	FarCards & C = farCards();
	if ( !v.ok || !fcDevNative( why ) )
		return false;
	auto it = C.bufs.find( key );
	if ( it == C.bufs.end() || !it->second.buf ) {
		why = "no native texel buffer of that key";
		return false;
	}
	if ( !bytes )
		return true;
	if ( !data || dstOffset + bytes > std::size_t( it->second.bytes ) ) {
		why = "farTexelBufferUploadNative: null data or out of range";
		return false;
	}
	// Wave 151B: fast path — persistently mapped HOST_COHERENT direct memcpy (Vulkan 1.2 §7.9: visible to subsequent vkQueueSubmit)
	if ( it->second.mapped ) {
		std::memcpy( it->second.mapped + dstOffset, data, bytes );
		return true;
	}
	drain();
	VkBuffer stg = VK_NULL_HANDLE;
	VkDeviceMemory stgMem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = VkDeviceSize( bytes );
	bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &stg ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br {};
		v.vkGetBufferMemoryRequirements( v.dev, stg, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		void * p = nullptr;
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &stgMem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, stg, stgMem, 0 ) == VK_SUCCESS
			&& v.vkMapMemory( v.dev, stgMem, 0, VkDeviceSize( bytes ), 0, &p ) == VK_SUCCESS && p != nullptr;
		if ( ok ) {
			std::memcpy( p, data, bytes );
			v.vkUnmapMemory( v.dev, stgMem );
		}
	}
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	ok = ok && v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS;
	if ( ok ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkMemoryBarrier pre { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		pre.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT | VK_ACCESS_MEMORY_READ_BIT;
		pre.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &pre, 0, nullptr, 0, nullptr );
		VkBufferCopy c { 0, VkDeviceSize( dstOffset ), VkDeviceSize( bytes ) };
		C.d.vkCmdCopyBuffer( cmd, stg, it->second.buf, 1, &c );
		VkMemoryBarrier post { VK_STRUCTURE_TYPE_MEMORY_BARRIER };
		post.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
		post.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		v.vkCmdPipelineBarrier( cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 1, &post, 0, nullptr, 0, nullptr );
		v.vkEndCommandBuffer( cmd );
		ok = oneShot( cmd, fence );
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( stg )
		v.vkDestroyBuffer( v.dev, stg, nullptr );
	if ( stgMem )
		v.vkFreeMemory( v.dev, stgMem, nullptr );
	if ( !ok )
		why = "farTexelBufferUploadNative failed";
	return ok;
}

bool farTexelBufferSetNative( std::uintptr_t key, const void * data, std::size_t bytes, unsigned glFmt, std::string & why )
{
	if ( !farTexelBufferNative( key, glFmt, bytes, why ) )
		return false;
	return !data || !bytes ? true : farTexelBufferUploadNative( key, data, bytes, 0, why );
}

void farTexelBufferDrop( std::uintptr_t key )
{
	FarCards & C = farCards();
	auto it = C.bufs.find( key );
	if ( it == C.bufs.end() )
		return;
	drain();
	vk().vkDeviceWaitIdle( vk().dev );
	C.st.mb -= it->second.mb;
	C.st.dropped++;
	fcBufFree( it->second, !view().native && gl().ok );
	C.bufs.erase( it );
}

// the bytes as the present device sees them (the gates compare them with what GL wrote; GL finished first)
bool farTexelBufferRead( std::uintptr_t key, std::vector<std::uint8_t> & out, std::string & why )
{
	Vk & v = vk();
	FarCards & C = farCards();
	auto it = C.bufs.find( key );
	if ( it == C.bufs.end() || !it->second.buf ) {
		why = "no far-card texel buffer of that key";
		return false;
	}
	const FcBuf & s = it->second;
	drain();
	v.vkDeviceWaitIdle( v.dev );
	VkBuffer buf = VK_NULL_HANDLE;
	VkDeviceMemory mem = VK_NULL_HANDLE;
	VkBufferCreateInfo bci { VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO };
	bci.size = s.bytes;
	bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
	bool ok = v.vkCreateBuffer( v.dev, &bci, nullptr, &buf ) == VK_SUCCESS;
	if ( ok ) {
		VkMemoryRequirements br;
		v.vkGetBufferMemoryRequirements( v.dev, buf, &br );
		VkMemoryAllocateInfo ai { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO };
		ai.allocationSize = br.size;
		ai.memoryTypeIndex = memType( br.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT );
		ok = ai.memoryTypeIndex != UINT32_MAX && v.vkAllocateMemory( v.dev, &ai, nullptr, &mem ) == VK_SUCCESS
			&& v.vkBindBufferMemory( v.dev, buf, mem, 0 ) == VK_SUCCESS;
	}
	VkCommandBufferAllocateInfo cai { VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO };
	cai.commandPool = v.pool;
	cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	cai.commandBufferCount = 1;
	VkCommandBuffer cmd = VK_NULL_HANDLE;
	VkFence fence = VK_NULL_HANDLE;
	VkFenceCreateInfo fi { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	ok = ok && v.vkAllocateCommandBuffers( v.dev, &cai, &cmd ) == VK_SUCCESS && v.vkCreateFence( v.dev, &fi, nullptr, &fence ) == VK_SUCCESS;
	if ( ok ) {
		VkCommandBufferBeginInfo bi { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO };
		bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
		v.vkBeginCommandBuffer( cmd, &bi );
		VkBufferCopy c { 0, 0, s.bytes };
		C.d.vkCmdCopyBuffer( cmd, s.buf, buf, 1, &c );
		v.vkEndCommandBuffer( cmd );
		ok = oneShot( cmd, fence );
	}
	if ( ok ) {
		void * p = nullptr;
		ok = v.vkMapMemory( v.dev, mem, 0, s.bytes, 0, &p ) == VK_SUCCESS;
		if ( ok ) {
			out.assign( static_cast<const std::uint8_t *>( p ), static_cast<const std::uint8_t *>( p ) + s.bytes );
			v.vkUnmapMemory( v.dev, mem );
		}
	}
	if ( cmd )
		v.vkFreeCommandBuffers( v.dev, v.pool, 1, &cmd );
	if ( fence )
		v.vkDestroyFence( v.dev, fence, nullptr );
	if ( buf )
		v.vkDestroyBuffer( v.dev, buf, nullptr );
	if ( mem )
		v.vkFreeMemory( v.dev, mem, nullptr );
	if ( !ok )
		why = "the far-card texel buffer's read back failed";
	return ok;
}

std::uint32_t farTexelBufferMax()
{
	std::string why;
	fcDev( why );  // the Vulkan half reads the limit even where GL's entry points are missing
	return farCards().d.maxTexels;
}

// 3. the far cards' set, read from the module itself (the HLSL's registers after fx()'s shifts), so the layout follows
//    the shader and a resource the HLSL gains or drops cannot leave the two apart
bool farSetReflect( const std::uint32_t * w, std::size_t n, FarSetCounts & out, std::string & why )
{
	out = FarSetCounts();
	if ( !w || n < 5 || w[0] != 0x07230203u ) {
		why = "not SPIR-V";
		return false;
	}
	struct Img
	{
		std::uint32_t dim = 0, arrayed = 0, sampled = 0;
	};
	std::map<std::uint32_t, std::uint32_t> binding, setOf, ptrTo, varPtr, varStorage, loadOf;
	std::map<std::uint32_t, Img> images;
	std::map<std::uint32_t, int> samplerTypes, structs;
	std::vector<std::uint32_t> drefSampled;  // OpSampledImage results a depth-compare sample reads
	std::map<std::uint32_t, std::uint32_t> sampledSampler;  // OpSampledImage result -> the sampler value
	for ( std::size_t i = 5; i < n; ) {
		const std::uint32_t op = w[i] & 0xFFFFu, wc = w[i] >> 16;
		if ( !wc || i + wc > n ) {
			why = "a broken instruction at word " + std::to_string( i );
			return false;
		}
		const std::uint32_t * a = w + i + 1;
		switch ( op ) {
		case 71:  // OpDecorate
			if ( wc >= 4 && a[1] == 33 )
				binding[a[0]] = a[2];
			else if ( wc >= 4 && a[1] == 34 )
				setOf[a[0]] = a[2];
			break;
		case 25:  // OpTypeImage
			if ( wc >= 9 )
				images[a[0]] = { a[2], a[4], a[6] };
			break;
		case 26: samplerTypes[a[0]] = 1; break;  // OpTypeSampler
		case 30: structs[a[0]] = 1; break;       // OpTypeStruct
		case 32:                                  // OpTypePointer
			if ( wc >= 4 )
				ptrTo[a[0]] = a[2];
			break;
		case 59:  // OpVariable
			if ( wc >= 4 ) {
				varPtr[a[1]] = a[0];
				varStorage[a[1]] = a[2];
			}
			break;
		case 61:  // OpLoad
		case 83:  // OpCopyObject
			if ( wc >= 4 )
				loadOf[a[1]] = loadOf.count( a[2] ) ? loadOf[a[2]] : a[2];
			break;
		case 86:  // OpSampledImage
			if ( wc >= 5 )
				sampledSampler[a[1]] = loadOf.count( a[3] ) ? loadOf[a[3]] : a[3];
			break;
		case 89: case 90: case 91: case 92: case 97:  // the Dref samples and gathers
			if ( wc >= 4 )
				drefSampled.push_back( loadOf.count( a[2] ) ? loadOf[a[2]] : a[2] );
			break;
		default: break;
		}
		i += wc;
	}
	std::map<std::uint32_t, int> compareVars;
	for ( std::uint32_t s : drefSampled ) {
		auto it = sampledSampler.find( s );
		if ( it != sampledSampler.end() )
			compareVars[it->second] = 1;
	}
	std::map<std::uint32_t, FarSetSlot> binds;
	for ( const auto & kv : binding ) {
		const std::uint32_t var = kv.first;
		if ( !varPtr.count( var ) )
			continue;  // a binding on something other than a variable
		if ( setOf.count( var ) && setOf[var] != 0 ) {
			why = "binding " + std::to_string( kv.second ) + " is in set " + std::to_string( setOf[var] ) + ", the far cards use set 0";
			return false;
		}
		const std::uint32_t t = ptrTo.count( varPtr[var] ) ? ptrTo[varPtr[var]] : 0;
		FarSetSlot s;
		s.binding = kv.second;
		if ( images.count( t ) ) {
			const Img & im = images[t];
			if ( im.sampled != 1 ) {
				why = "binding " + std::to_string( s.binding ) + " is a storage image / texel buffer: the far cards read only";
				return false;
			}
			s.kind = im.dim == 5 ? 2 : 1;
			s.dim = int( im.dim );
			s.arrayed = im.arrayed != 0;
		} else if ( samplerTypes.count( t ) ) {
			s.kind = 3;
			s.compare = compareVars.count( var ) != 0;
		} else if ( structs.count( t ) && varStorage[var] == 2 ) {
			s.kind = 0;
		} else {
			why = "binding " + std::to_string( s.binding ) + " has a type the far cards' set does not take (an array, a combined sampler, a storage buffer)";
			return false;
		}
		if ( binds.count( s.binding ) ) {
			why = "binding " + std::to_string( s.binding ) + " is declared twice";
			return false;
		}
		binds[s.binding] = s;
	}
	for ( const auto & kv : binds ) {
		const FarSetSlot & s = kv.second;
		out.binds.push_back( s );
		out.ubos += s.kind == 0;
		out.images += s.kind == 1;
		out.texelBuffers += s.kind == 2;
		out.samplers += s.kind == 3;
		out.compareSamplers += s.kind == 3 && s.compare;
		out.cubeArrays += s.kind == 1 && s.dim == 3 && s.arrayed;
	}
	return true;
}

bool farCardsSet( FarSetCounts & out, std::string & why, int vi )
{
	Vk & v = vk();
	FarCards & C = farCards();
	if ( !v.ok ) {
		why = "no present device";
		return false;
	}
	if ( vi < 0 || vi > 2 ) {
		why = "no far-card twin " + std::to_string( vi ) + " (0 base, 1 RT, 2 DG)";
		return false;
	}
	FarCards::FcVar & P = C.var[vi];
	if ( P.set ) {
		out = P.counts;
		return true;
	}
	// lane VKFLIGHT17: the twin's module words (farcards_view_ps FOGLEAK, _rt_ps the all-on key, _dg_ps the DG key)
	const std::uint32_t * psW = vi == 1 ? vkframe_farcards_view_rt_ps_spv : vi == 2 ? vkframe_farcards_view_dg_ps_spv : vkframe_farcards_view_ps_spv;
	const std::size_t psBytes = vi == 1 ? sizeof( vkframe_farcards_view_rt_ps_spv ) : vi == 2 ? sizeof( vkframe_farcards_view_dg_ps_spv )
		: sizeof( vkframe_farcards_view_ps_spv );
	if ( !farSetReflect( psW, psBytes / 4, P.counts, why ) )
		return false;
	if ( P.counts.cubeArrays && !fcFeatures( false, true, why ) )
		return false;
	// lane VKFAR2: the vertex stage (impostor_instez_vs) shares the set: b0 with the pixel stage, its own b31 at 32 and its
	// texel buffers at 96 / 97, as vkframe_spirv.sh's fxc() places them (read from its module; anything else refuses)
	FarSetCounts vsc;
	if ( !farSetReflect( vkframe_farcards_view_vs_spv, sizeof( vkframe_farcards_view_vs_spv ) / 4, vsc, why ) ) {
		why = "the far cards' vertex stage: " + why;
		return false;
	}
	std::vector<VkDescriptorSetLayoutBinding> lb;
	std::map<VkDescriptorType, std::uint32_t> sizes;
	auto typeOf = []( int kind ) {
		return kind == 0 ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER : kind == 1 ? VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE
			: kind == 2 ? VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER : VK_DESCRIPTOR_TYPE_SAMPLER;
	};
	for ( const FarSetSlot & s : P.counts.binds ) {
		const VkDescriptorType t = typeOf( s.kind );
		lb.push_back( { s.binding, t, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr } );
		sizes[t] += kFcSets;
	}
	for ( const FarSetSlot & s : vsc.binds ) {
		const bool want = ( s.binding == 0 || s.binding == 32 ) ? s.kind == 0 : ( s.binding == 96 || s.binding == 97 ) && s.kind == 2;
		if ( !want ) {
			why = "the far cards' vertex stage has binding " + std::to_string( s.binding ) + " of kind " + std::to_string( s.kind )
				+ " (it takes b0 at 0, b31 at 32, two texel buffers at 96 / 97)";
			return false;
		}
		bool shared = false;
		for ( VkDescriptorSetLayoutBinding & b : lb )
			if ( b.binding == s.binding ) {
				if ( b.descriptorType != typeOf( s.kind ) ) {
					why = "binding " + std::to_string( s.binding ) + " has another type in the vertex stage";
					return false;
				}
				b.stageFlags |= VK_SHADER_STAGE_VERTEX_BIT;
				shared = true;
			}
		if ( !shared ) {
			lb.push_back( { s.binding, typeOf( s.kind ), 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr } );
			sizes[typeOf( s.kind )] += kFcSets;
		}
	}
	if ( vsc.binds.size() != 4 ) {
		why = "the far cards' vertex stage declares " + std::to_string( vsc.binds.size() ) + " bindings, not 4";
		return false;
	}
	std::vector<VkDescriptorPoolSize> ps;
	for ( const auto & kv : sizes )
		ps.push_back( { kv.first, kv.second } );
	VkDescriptorSetLayoutCreateInfo li { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO };
	li.bindingCount = std::uint32_t( lb.size() );
	li.pBindings = lb.data();
	VkDescriptorPoolCreateInfo pi { VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO };
	pi.maxSets = kFcSets;
	pi.poolSizeCount = std::uint32_t( ps.size() );
	pi.pPoolSizes = ps.data();
	bool ok = v.vkCreateDescriptorSetLayout( v.dev, &li, nullptr, &P.setLayout ) == VK_SUCCESS
		&& v.vkCreateDescriptorPool( v.dev, &pi, nullptr, &P.pool ) == VK_SUCCESS;
	if ( ok ) {
		std::vector<VkDescriptorSetLayout> lays( kFcSets, P.setLayout );
		P.sets.assign( kFcSets, VK_NULL_HANDLE );
		VkDescriptorSetAllocateInfo ai { VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO };
		ai.descriptorPool = P.pool;
		ai.descriptorSetCount = kFcSets;
		ai.pSetLayouts = lays.data();
		VkPipelineLayoutCreateInfo pl { VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO };
		pl.setLayoutCount = 1;
		pl.pSetLayouts = &P.setLayout;
		ok = v.vkAllocateDescriptorSets( v.dev, &ai, P.sets.data() ) == VK_SUCCESS
			&& v.vkCreatePipelineLayout( v.dev, &pl, nullptr, &P.pipeLayout ) == VK_SUCCESS
			&& fxModule( psW, psBytes, P.ps )
			&& ( C.vs || fxModule( vkframe_farcards_view_vs_spv, sizeof( vkframe_farcards_view_vs_spv ), C.vs ) );
		P.set = ok ? P.sets[0] : VK_NULL_HANDLE;
	}
	if ( !ok ) {
		why = "the far cards' set layout / pool / set / pipeline layout / module failed on the present device";
		drain();
		v.vkDeviceWaitIdle( v.dev );
		fcSetFree();
		return false;
	}
	out = P.counts;
	return true;
}
}  // namespace WwVkPresent
